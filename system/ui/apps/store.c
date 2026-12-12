/* Nur OS — Do'kon: ilovalar omboridan paketlarni yuklab olib o'rnatish.
 *
 * Ombor va indeks formati — repo.h. Yuklangan paketning SHA-256'i indeksdagi bilan
 * solishtiriladi; o'rnatishni shell (pkg) bajaradi — u imzoni, muallif kalitining
 * ishonchliligini, arxitekturani va versiyani tekshiradi.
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
#include "../repo.h"
#include "../ui.h"

#define MAX_ITEMS REPO_MAX

typedef struct {
    repo_item_t r;
    int state;            /* 0 — tayyor, 1 — yuklanmoqda, 2 — o'rnatilmoqda, 3 — navbatda */
    time_t deadline;
    char path[512];       /* yuklangan paket (shell o'rnatgach o'chiradi) */
    int installed_vcode;  /* -1 — o'rnatilmagan */
} item_t;

static item_t items[MAX_ITEMS];
static int nitems, loaded, loading_err;
static char base_url[256], err_msg[128];
static fetch_t idx, sigf, dl;
static int idx_ready, sig_ready;
static char repo_name[96]; /* imzo tasdiqlangan ombor nomi */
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

static void request_index(void) {
    char url[384];
    repo_url(base_url, sizeof(base_url));
    repo_file_url("index.txt", url, sizeof(url));
    loading_err = 0;
    idx_ready = sig_ready = 0;
    fetch_start(&idx, url); /* imzo indeksdan keyin (ketma-ket) */
}

static void refresh_installed(void) {
    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        it->installed_vcode = pkgdb_version(it->r.id);
        if (it->state == 2 && it->installed_vcode >= it->r.vcode) {
            it->state = 0;
            unlink(it->path);
        }
        /* shell paket faylini o'chirdi, lekin versiya o'zgarmadi — o'rnatilmadi (sababi bildirishnomada) */
        if (it->state == 2 && (access(it->path, F_OK) != 0 || time(NULL) > it->deadline)) it->state = 0;
    }
}

static void parse_index(const char *body) {
    static repo_item_t tmp[MAX_ITEMS];
    int n = repo_parse(body, tmp, MAX_ITEMS);
    for (int i = 0; i < n; i++) {
        memset(&items[i], 0, sizeof(items[i]));
        items[i].r = tmp[i];
    }
    nitems = n;
    refresh_installed();
}

static int updates_count(void) {
    int c = 0;
    for (int i = 0; i < nitems; i++)
        if (items[i].installed_vcode >= 0 && items[i].installed_vcode < items[i].r.vcode) c++;
    return c;
}

static void open_app(void) {
    if (!loaded || time(NULL) - loaded_at > 60) request_index();
    refresh_installed();
}

/* ---------- Chizish ---------- */
static rect_t update_all_btn(rect_t c) { return rect_make(c.x + DP(24), c.y + DP(146), c.w - DP(48), DP(80)); }
static rect_t list_area(rect_t c) {
    int top = updates_count() ? DP(246) : DP(150);
    return rect_make(c.x, c.y + top, c.w, c.h - top);
}
#define CARD_H DP(196)

static rect_t item_button(rect_t card) {
    return rect_make(card.x + card.w - DP(24) - DP(200), card.y + card.h - DP(24) - DP(64), DP(200), DP(64));
}

static void button_state(const item_t *it, const char **label, uint32_t *bg, uint32_t *fg) {
    *fg = RGB(255, 255, 255);
    *bg = theme.accent;
    if (it->state == 1) { *label = "Yuklanmoqda..."; *bg = theme.surface2; *fg = theme.text2; }
    else if (it->state == 3) { *label = "Navbatda"; *bg = theme.surface2; *fg = theme.text2; }
    else if (it->state == 2) { *label = "Oʻrnatilmoqda..."; *bg = theme.surface2; *fg = theme.text2; }
    else if (it->installed_vcode < 0) *label = "Oʻrnatish";
    else if (it->installed_vcode < it->r.vcode) *label = "Yangilash";
    else { *label = "Oʻrnatilgan"; *bg = theme.surface2; *fg = theme.text2; }
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Doʻkon");
    char buf[200];
    const char *host = strstr(base_url, "://");
    int https = !strncmp(base_url, "https://", 8);
    if (loaded && repo_name[0])
        snprintf(buf, sizeof(buf), "%.80s · imzo ✓%s", repo_name, https ? " · HTTPS" : " · HTTP");
    else
        snprintf(buf, sizeof(buf), "Ombor: %.160s%s", host ? host + 3 : base_url, https ? " · HTTPS" : " · himoyasiz (HTTP)");
    text_draw(s, FONT_REGULAR, DP(23), c.x + DP(32), c.y + DP(100), https ? theme.text2 : theme.danger, buf);
    int nup = loaded ? updates_count() : 0;
    if (nup) {
        int busy = 0;
        for (int i = 0; i < nitems; i++) busy |= items[i].state != 0;
        snprintf(buf, sizeof(buf), busy ? "Yangilanmoqda..." : "Hammasini yangilash (%d)", nup);
        ui_button(s, update_all_btn(c), buf, busy ? theme.surface2 : theme.accent, busy ? theme.text2 : RGB(255, 255, 255), DP(26));
    }

    rect_t area = list_area(c);
    if (!loaded) {
        const char *msg = loading_err && !idx.busy && !sigf.busy ? err_msg : "Ilovalar roʻyxati yuklanmoqda...";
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
        app_t tmp = { .c1 = it->r.c1, .c2 = it->r.c2, .icon_text = it->r.icon_text[0] ? it->r.icon_text : "?" };
        ui_app_icon(s, &tmp, rect_make(card.x + DP(24), card.y + DP(24), DP(96), DP(96)));
        text_draw(s, FONT_SEMIBOLD, DP(30), card.x + DP(144), card.y + DP(18), theme.text, it->r.name);
        const char *dev = it->r.developer[0] ? it->r.developer : "Nomaʼlum muallif";
        text_draw(s, FONT_MEDIUM, DP(22), card.x + DP(144), card.y + DP(60), it->r.developer[0] ? theme.accent : theme.danger, dev);
        snprintf(buf, sizeof(buf), "Versiya %s · %.1f MB%s", it->r.version, it->r.size / 1048576.0,
                 strstr(it->r.perms, "internet") ? " · Internet" : "");
        text_draw(s, FONT_REGULAR, DP(22), card.x + DP(144), card.y + DP(92), theme.text2, buf);
        rect_t btn = item_button(card);
        text_wrap(s, FONT_REGULAR, DP(23), rect_make(card.x + DP(24), card.y + DP(134), btn.x - card.x - DP(40), DP(60)),
                  DP(30), theme.text, it->r.desc, 2, NULL, NULL);
        const char *label;
        uint32_t bg, fg;
        button_state(it, &label, &bg, &fg);
        ui_button(s, btn, label, bg, fg, DP(24));
    }
    gfx_reset_clip(s);
}

static void install(int i) {
    item_t *it = &items[i];
    if ((it->state && it->state != 3) || dl.busy) return;
    char url[400], rel[160];
    repo_file_url(it->r.file, url, sizeof(url));
    snprintf(rel, sizeof(rel), "%s", it->r.file);
    app_data_path("store", dl_path, sizeof(dl_path), rel);
    it->state = 1;
    snprintf(it->path, sizeof(it->path), "%s", dl_path);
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
    if (updates_count() && ui_tapped(ev, update_all_btn(c))) {
        for (int i = 0; i < nitems; i++)
            if (items[i].state == 0 && items[i].installed_vcode >= 0 && items[i].installed_vcode < items[i].r.vcode)
                items[i].state = 3;
        return;
    }
    scroll_event(&sc, ev, area);
    if (ev->type != EV_POINTER_UP || sc.moved) return;
    int y = area.y - (int)sc.offset;
    for (int i = 0; i < nitems; i++, y += CARD_H + DP(16)) {
        rect_t card = rect_make(c.x + DP(24), y, c.w - DP(48), CARD_H);
        item_t *it = &items[i];
        if (ui_tapped(ev, item_button(card)) && it->state == 0 && it->installed_vcode < it->r.vcode) {
            if (dl.busy) it->state = 3; /* boshqasi yuklanayotgan bo'lsa — navbatga */
            else install(i);
        }
    }
}

static int tick(void) {
    int r = 0;
    if (fetch_poll(&idx)) {
        idx_ready = 1;
        if (idx.status == 200) {
            char url[384];
            repo_file_url("index.txt.sig", url, sizeof(url));
            fetch_start(&sigf, url);
        }
    }
    if (fetch_poll(&sigf)) sig_ready = 1;
    if (idx_ready && (sig_ready || idx.status != 200)) {
        idx_ready = sig_ready = 0;
        char verr[96];
        if (idx.status == 200 &&
            repo_verify(idx.body, sigf.status == 200 ? sigf.body : NULL, repo_name, sizeof(repo_name), verr, sizeof(verr)) < 0) {
            /* imzosiz yoki soxta indeks — ilovalar ko'rsatilmaydi */
            loading_err = 1;
            loaded = 0;
            repo_name[0] = 0;
            snprintf(err_msg, sizeof(err_msg), "Ombor tekshiruvdan oʻtmadi: %s", verr);
        } else if (idx.status == 200) {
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
        char sha[65] = "";
        if (dl.status == 200 && it->r.sha256[0] && (pkg_file_sha256(dl_path, sha) < 0 || strcmp(sha, it->r.sha256))) {
            unlink(dl_path);
            it->state = 0;
            notify_post("Doʻkon", "Paket buzilgan yoki oʻzgartirilgan (SHA-256 mos emas) — oʻrnatilmadi");
        } else if (dl.status == 200) {
            it->state = 2;
            it->deadline = time(NULL) + 60;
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
    /* Navbat: bittadan yuklab o'rnatamiz */
    if (!dl.busy) {
        int installing = 0, next = -1;
        for (int i = 0; i < nitems; i++) {
            if (items[i].state == 1) installing = 1; /* o'rnatishni shell parallel bajaradi */
            if (items[i].state == 3 && next < 0) next = i;
        }
        if (!installing && next >= 0) { install(next); r = 1; }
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
