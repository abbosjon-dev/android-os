/* Nur OS — mavzu va umumiy vidjetlar. */
#include "ui.h"
#include "image.h"

#include <string.h>

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "ipc.h"
#include "net.h"
#include "perms.h"
#include "prefs.h"
#include "sysinfo.h"

float ui_scale = 1.0f;
theme_t theme;
pointer_t ptr;

const char *const uz_weekdays[7] = {
    "Yakshanba", "Dushanba", "Seshanba", "Chorshanba", "Payshanba", "Juma", "Shanba",
};
const char *const uz_months[12] = {
    "yanvar", "fevral", "mart", "aprel", "may", "iyun",
    "iyul", "avgust", "sentabr", "oktabr", "noyabr", "dekabr",
};

void theme_set(int dark) {
    theme.dark = dark;
    if (dark) {
        theme.bg = RGB(14, 15, 20);
        theme.surface = RGB(28, 30, 38);
        theme.surface2 = RGB(44, 47, 58);
        theme.text = RGB(240, 242, 248);
        theme.text2 = RGB(150, 156, 172);
        theme.divider = RGB(48, 51, 62);
    } else {
        theme.bg = RGB(242, 243, 248);
        theme.surface = RGB(255, 255, 255);
        theme.surface2 = RGB(228, 230, 238);
        theme.text = RGB(20, 22, 30);
        theme.text2 = RGB(108, 114, 130);
        theme.divider = RGB(226, 228, 236);
    }
    theme.accent = RGB(64, 112, 255);
    theme.on_accent = RGB(255, 255, 255);
    theme.danger = RGB(235, 72, 72);
}

void ptr_update(const event_t *ev) {
    switch (ev->type) {
    case EV_POINTER_DOWN:
        ptr.down = 1;
        ptr.start_x = ptr.x = ev->x;
        ptr.start_y = ptr.y = ev->y;
        break;
    case EV_POINTER_MOVE:
        ptr.x = ev->x; ptr.y = ev->y;
        break;
    case EV_POINTER_UP:
        ptr.down = 0;
        ptr.x = ev->x; ptr.y = ev->y;
        break;
    default:
        break;
    }
}

int ui_pressed(rect_t r) {
    return ptr.down && rect_contains(r, ptr.start_x, ptr.start_y) && rect_contains(r, ptr.x, ptr.y);
}

int ui_tapped(const event_t *ev, rect_t r) {
    if (ev->type != EV_POINTER_UP) return 0;
    /* Barmoq ancha surilgan bo'lsa — bu teginish emas, surish. */
    int dx = ev->x - ptr.start_x, dy = ev->y - ptr.start_y;
    if (dx * dx + dy * dy > DP(28) * DP(28)) return 0;
    return rect_contains(r, ptr.start_x, ptr.start_y) && rect_contains(r, ev->x, ev->y);
}

void (*ui_pref_hook)(const char *key, int value);

void ui_set_pref(const char *key, int value) {
    if (ui_pref_hook) {
        prefs_set_local(key, value);
        ui_pref_hook(key, value);
    } else {
        prefs_set_int(key, value);
    }
}

void theme_toggle(void) {
    theme_set(!theme.dark);
    ui_set_pref("dark_mode", theme.dark);
}

int ui_animations(void) { return prefs_get_int("animations", 1); }
void ui_set_animations(int on) { ui_set_pref("animations", on); }

static double mono_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void scroll_event(scroll_t *sc, const event_t *ev, rect_t area) {
    sc->view_h = area.h;
    switch (ev->type) {
    case EV_POINTER_DOWN:
        if (!rect_contains(area, ev->x, ev->y)) return;
        sc->dragging = 1;
        sc->moved = 0;
        sc->velocity = 0;
        sc->last_y = ev->y;
        sc->last_t = mono_now();
        break;
    case EV_POINTER_MOVE:
        if (!sc->dragging) return;
        if (abs(ev->y - ptr.start_y) > DP(20)) sc->moved = 1;
        if (sc->moved) {
            double t = mono_now(), dt = t - sc->last_t;
            float d = (float)(sc->last_y - ev->y);
            sc->offset += d;
            if (dt > 0) sc->velocity = 0.6f * sc->velocity + 0.4f * (float)(d / dt);
            sc->last_y = ev->y;
            sc->last_t = t;
        }
        break;
    case EV_POINTER_UP:
        sc->dragging = 0;
        if (mono_now() - sc->last_t > 0.1) sc->velocity = 0;
        break;
    default:
        break;
    }
}

int scroll_tick(scroll_t *sc, int content_h) {
    static double last;
    double t = mono_now(), dt = last > 0 ? t - last : 0.016;
    if (dt > 0.05) dt = 0.05;
    last = t;
    float max = (float)(content_h - sc->view_h);
    if (max < 0) max = 0;
    int moving = 0;
    if (!sc->dragging && sc->velocity != 0) {
        sc->offset += sc->velocity * (float)dt;
        sc->velocity *= 0.94f;
        if (sc->velocity > -20 && sc->velocity < 20) sc->velocity = 0;
        moving = 1;
    }
    if (!sc->dragging) {
        if (sc->offset < 0) { sc->offset *= 0.6f; if (sc->offset > -1) sc->offset = 0; else moving = 1; sc->velocity = 0; }
        if (sc->offset > max) { sc->offset = max + (sc->offset - max) * 0.6f; if (sc->offset - max < 1) sc->offset = max; else moving = 1; sc->velocity = 0; }
    }
    return moving || sc->dragging;
}

void ui_button(surface_t *s, rect_t r, const char *label, uint32_t bg, uint32_t fg, int size) {
    uint32_t c = bg;
    if (ui_pressed(r)) c = color_mix(bg, theme.dark ? RGB(255, 255, 255) : RGB(0, 0, 0), 40);
    gfx_fill_rrect(s, r, r.h < DP(120) ? r.h / 2 : DP(28), c);
    text_draw_in(s, FONT_MEDIUM, size, r, ALIGN_CENTER, fg, label);
}

void ui_toggle(surface_t *s, rect_t r, int on) {
    gfx_fill_rrect(s, r, r.h / 2, on ? theme.accent : theme.surface2);
    float knob = r.h * 0.5f - DP(4);
    float cx = on ? r.x + r.w - r.h * 0.5f : r.x + r.h * 0.5f;
    gfx_fill_circle(s, cx, r.y + r.h * 0.5f, knob, RGB(255, 255, 255));
}

void ui_progress(surface_t *s, rect_t r, float v, uint32_t fg, uint32_t bg) {
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    gfx_fill_rrect(s, r, r.h / 2, bg);
    int w = (int)(r.w * v);
    if (w > 0) {
        if (w < r.h) w = r.h;
        gfx_fill_rrect(s, rect_make(r.x, r.y, w, r.h), r.h / 2, fg);
    }
}

rect_t ui_header(surface_t *s, rect_t c, const char *title) {
    text_draw(s, FONT_SEMIBOLD, DP(52), c.x + DP(32), c.y + DP(24), theme.text, title);
    return rect_make(c.x, c.y + DP(112), c.w, c.h - DP(112));
}

int ui_status_audio;

void ui_status_bar(surface_t *s, int h, uint32_t fg) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text_draw_in(s, FONT_SEMIBOLD, DP(26), rect_make(DP(32), 0, DP(200), h), ALIGN_LEFT, fg, buf);

    /* O'ng tomonda: signal belgisi va batareya */
    int right = s->w - DP(32);
    int bh = DP(18), bw = DP(36), by = (h - bh) / 2;
    int pct = sys_battery_percent();
    if (pct < 0) pct = 100;
    rect_t body = rect_make(right - bw - DP(4), by, bw, bh);
    gfx_stroke_rrect(s, body, DP(5), DP(2), WITH_ALPHA(fg, 200));
    gfx_fill_rrect(s, rect_make(right - DP(3), by + bh / 3, DP(3), bh / 3), DP(1), WITH_ALPHA(fg, 200));
    rect_t fill = rect_inset(body, DP(4));
    fill.w = fill.w * pct / 100;
    gfx_fill_rrect(s, fill, DP(2), fg);

    /* Tarmoq belgisi: simli (netd) yoki Wi-Fi (wifid) holati bo'yicha */
    static net_state_t ns;
    static wifi_status_t ws;
    static time_t last_check;
    if (now != last_check) { net_get_state(&ns); wifi_get_status(&ws); last_check = now; }
    int wifi_up = !ns.up && !strcmp(ws.state, "connected");
    int level = ns.up ? 3 : wifi_up ? wifi_level(ws.signal) : -1;
    float cx = body.x - DP(34), base = by + bh + DP(1);
    for (int k = 1; k <= 3; k++) {
        float R = DP(7) * k;
        uint32_t c = level >= k ? fg : WITH_ALPHA(fg, 80);
        for (int i = 0; i < 6; i++) {
            float a0 = (float)M_PI * (1.25f + 0.5f * i / 6), a1 = (float)M_PI * (1.25f + 0.5f * (i + 1) / 6);
            gfx_line(s, cx + cosf(a0) * R, base + sinf(a0) * R, cx + cosf(a1) * R, base + sinf(a1) * R, DP(3), c);
        }
    }
    gfx_fill_circle(s, cx, base - DP(1), DP(2.5f), level >= 0 ? fg : WITH_ALPHA(fg, 80));
    if (level < 0) gfx_line(s, cx - DP(14), base - DP(20), cx + DP(14), base + DP(2), DP(3), fg);

    /* Ovoz chiqyapti: nota belgisi */
    if (ui_status_audio) {
        float nx = cx - DP(40), ny = base - DP(4);
        gfx_fill_circle(s, nx, ny, DP(4.5f), fg);
        gfx_fill_circle(s, nx + DP(12), ny - DP(3), DP(4.5f), fg);
        gfx_line(s, nx + DP(4), ny, nx + DP(4), ny - DP(17), DP(2.2f), fg);
        gfx_line(s, nx + DP(16), ny - DP(3), nx + DP(16), ny - DP(20), DP(2.2f), fg);
        gfx_line(s, nx + DP(4), ny - DP(17), nx + DP(16), ny - DP(20), DP(4), fg);
    }
}

/* Rasmli ikonka: kerakli o'lchamga keltirilgan va burchaklari yumaloqlangan nusxa (kesh). */
static const uint32_t *icon_image(const app_t *a, int size) {
    static struct { const uint32_t *src; int size; uint32_t *px; } cache[24];
    static int next;
    for (int i = 0; i < 24; i++)
        if (cache[i].src == a->icon_px && cache[i].size == size && cache[i].px) return cache[i].px;
    uint32_t *px = image_scale(a->icon_px, a->icon_w, a->icon_h, size, size);
    if (!px) return NULL;
    float rad = size * 0.28f, half = size * 0.5f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            /* yumaloq to'rtburchak masofasi (anti-aliasing bilan) */
            float dx = fabsf(x + 0.5f - half) - (half - rad), dy = fabsf(y + 0.5f - half) - (half - rad);
            float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0;
            float d = sqrtf(ox * ox + oy * oy) - rad;
            float cov = d < -0.5f ? 1.f : d > 0.5f ? 0.f : 0.5f - d;
            uint32_t c = px[y * size + x];
            uint32_t al = (uint32_t)((c >> 24) * cov + 0.5f);
            px[y * size + x] = (c & 0xFFFFFFu) | al << 24;
        }
    int k = next++ % 24;
    free(cache[k].px); /* eski o'lcham (ko'rsatkich faqat chizish paytida ishlatiladi) */
    cache[k].src = a->icon_px;
    cache[k].size = size;
    cache[k].px = px;
    return px;
}

void ui_app_icon(surface_t *s, const app_t *a, rect_t r) {
    gfx_shadow(s, rect_make(r.x, r.y + DP(6), r.w, r.h), r.w / 4, DP(18), RGBA(0, 0, 0, 70));
    if (a->icon_px && a->icon_w > 0 && r.w > 0 && r.w <= 1024) {
        const uint32_t *px = icon_image(a, r.w);
        if (px) {
            gfx_blit(s, r.x, r.y, r.w, r.w, px, r.w);
            return;
        }
    }
    gfx_rrect_vgradient(s, r, r.w * 28 / 100, a->c1, a->c2);
    if (a->icon) a->icon(s, r);
    else if (a->icon_text && *a->icon_text)
        text_draw_in(s, FONT_SEMIBOLD, r.h * 46 / 100, rect_make(r.x, r.y - r.h / 40, r.w, r.h), ALIGN_CENTER,
                     RGB(255, 255, 255), a->icon_text);
}

void (*ui_system_hook)(int what);
void (*ui_sysreq_hook)(int type, const char *text, int a, int b);

void ui_request_perm(const char *app_id, unsigned perm, int granted) {
    if (ui_sysreq_hook) ui_sysreq_hook(MSG_SET_PERM, app_id, (int)perm, granted);
    else perm_set(app_id, perm, granted); /* shell ichida (test rejimi) */
}

void ui_request_uninstall(const char *app_id) {
    if (ui_sysreq_hook) ui_sysreq_hook(MSG_UNINSTALL, app_id, 0, 0);
}

void (*ui_lock_hook)(int op);

void ui_request_lock(int op) {
    if (ui_sysreq_hook) ui_sysreq_hook(MSG_LOCK, "", op, 0);
    else if (ui_lock_hook) ui_lock_hook(op);
}

void (*ui_alert_hook)(void);
void ui_request_alert(void) {
    if (ui_sysreq_hook) ui_sysreq_hook(MSG_ALERT, "", 0, 0);
    else if (ui_alert_hook) ui_alert_hook();
}

void ui_request_install(const char *pkg_path) {
    if (ui_sysreq_hook) ui_sysreq_hook(MSG_INSTALL, pkg_path, 0, 0);
}

void ui_request_reboot(void) {
    if (ui_system_hook) { ui_system_hook(SYS_REQ_REBOOT); return; }
    sync();
    if (getpid() != 1) kill(1, SIGUSR1);
}

void ui_request_poweroff(void) {
    if (ui_system_hook) { ui_system_hook(SYS_REQ_POWEROFF); return; }
    sync();
    if (getpid() != 1) kill(1, SIGUSR2);
}

/* ---------- Logotip: "nur" — yorug'lik ---------- */
void draw_logo(surface_t *s, float cx, float cy, float size) {
    rect_t r = rect_make((int)(cx - size / 2), (int)(cy - size / 2), (int)size, (int)size);
    gfx_shadow(s, rect_make(r.x, r.y + (int)(size * 0.05f), r.w, r.h), (int)(size * 0.28f), (int)(size * 0.14f),
               RGBA(255, 120, 60, 90));
    gfx_rrect_vgradient(s, r, (int)(size * 0.28f), RGB(255, 196, 70), RGB(255, 96, 110));
    float R = size * 0.17f;
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4.0f;
        gfx_line(s, cx + cosf(a) * R * 1.55f, cy + sinf(a) * R * 1.55f, cx + cosf(a) * R * 2.05f,
                 cy + sinf(a) * R * 2.05f, size * 0.055f, RGB(255, 255, 255));
    }
    gfx_fill_circle(s, cx, cy, R, RGB(255, 255, 255));
}

/* ---------- Almashinuv buferi ---------- */
static char clip_buf[CLIP_MAX + 1];
void (*ui_clip_hook)(int get, const char *text, int len);

void ui_clip_store(const char *text, int len) {
    if (len < 0) len = 0;
    if (len > CLIP_MAX) { /* UTF-8 belgini o'rtasidan kesmaslik */
        len = CLIP_MAX;
        while (len > 0 && ((unsigned char)text[len] & 0xC0) == 0x80) len--;
    }
    memcpy(clip_buf, text, (size_t)len);
    for (int i = 0; i < len; i++) /* NUL bo'lsa — matn shu yerda tugaydi */
        if (!clip_buf[i]) { len = i; break; }
    clip_buf[len] = 0;
}

void ui_clip_set(const char *text, int len) {
    ui_clip_store(text, len);
    if (ui_clip_hook) ui_clip_hook(0, clip_buf, (int)strlen(clip_buf));
}

int ui_clip_request(void) {
    if (!ui_clip_hook) return 1;
    ui_clip_hook(1, NULL, 0);
    return 0;
}

const char *ui_clip_text(void) { return clip_buf; }

/* ---------- Media: belgilar va kartochka ---------- */
void (*ui_media_hook)(const char *title, const char *artist, int state, int permille);

void ui_media_publish(const char *title, const char *artist, int state, int permille) {
    if (ui_media_hook) ui_media_hook(title ? title : "", artist ? artist : "", state, permille);
}

void ui_fill_tri(surface_t *s, float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c) {
    float px[3] = { x0, x1, x2 }, py[3] = { y0, y1, y2 };
    float miny = fminf(y0, fminf(y1, y2)), maxy = fmaxf(y0, fmaxf(y1, y2));
    for (int y = (int)miny; y <= (int)maxy; y++) {
        float yc = y + 0.5f, xs[3];
        int k = 0;
        for (int e = 0; e < 3; e++) {
            float ax = px[e], ay = py[e], bx = px[(e + 1) % 3], by = py[(e + 1) % 3];
            if ((ay <= yc && by > yc) || (by <= yc && ay > yc)) xs[k++] = ax + (yc - ay) / (by - ay) * (bx - ax);
        }
        if (k == 2) {
            float a = fminf(xs[0], xs[1]), b = fmaxf(xs[0], xs[1]);
            gfx_fill_rect(s, rect_make((int)(a + 0.5f), y, (int)(b + 0.5f) - (int)(a + 0.5f), 1), c);
        }
    }
    /* qirralarni silliqlash */
    gfx_line(s, x0, y0, x1, y1, 1.2f, c);
    gfx_line(s, x1, y1, x2, y2, 1.2f, c);
    gfx_line(s, x2, y2, x0, y0, 1.2f, c);
}

void ui_media_icon(surface_t *s, int kind, float cx, float cy, float r, uint32_t c) {
    if (kind == 0) {
        ui_fill_tri(s, cx - r * 0.38f, cy - r * 0.6f, cx - r * 0.38f, cy + r * 0.6f, cx + r * 0.62f, cy, c);
    } else if (kind == 1) {
        int w = (int)(r * 0.32f), h = (int)(r * 1.2f);
        gfx_fill_rrect(s, rect_make((int)(cx - r * 0.45f), (int)(cy - h / 2), w, h), w / 3, c);
        gfx_fill_rrect(s, rect_make((int)(cx + r * 0.45f) - w, (int)(cy - h / 2), w, h), w / 3, c);
    } else {
        float d = kind == 2 ? 1.0f : -1.0f;
        ui_fill_tri(s, cx - d * r * 0.5f, cy - r * 0.55f, cx - d * r * 0.5f, cy + r * 0.55f, cx + d * r * 0.35f, cy, c);
        int w = (int)(r * 0.2f) + 1;
        int bx = kind == 2 ? (int)(cx + r * 0.35f) : (int)(cx - r * 0.35f) - w;
        gfx_fill_rrect(s, rect_make(bx, (int)(cy - r * 0.55f), w, (int)(r * 1.1f)), w / 3, c);
    }
}

static rect_t media_btn(rect_t r, int i) { /* 0 — oldingi, 1 — ijro/pauza, 2 — keyingi */
    int bw = DP(76), x = r.x + r.w - DP(20) - (3 - i) * bw;
    return rect_make(x, r.y + DP(28), bw, r.h - DP(56));
}

int ui_media_card_hit(rect_t r, int x, int y) {
    static const int cmd[3] = { MEDIA_CMD_PREV, MEDIA_CMD_TOGGLE, MEDIA_CMD_NEXT };
    for (int i = 0; i < 3; i++)
        if (rect_contains(media_btn(r, i), x, y)) return cmd[i];
    return 0;
}

void ui_media_card(surface_t *s, rect_t r, const char *title, const char *artist, int playing, int permille,
                   uint32_t bg, uint32_t fg, uint32_t fg2) {
    gfx_fill_rrect(s, r, DP(28), bg);
    /* belgi: gradient kvadrat va nota */
    rect_t cv = rect_make(r.x + DP(22), r.y + DP(24), r.h - DP(48), r.h - DP(48));
    gfx_rrect_vgradient(s, cv, DP(14), RGB(255, 95, 120), RGB(200, 40, 90));
    float u = cv.w / 100.0f, cx = cv.x + cv.w * 0.48f, cy = cv.y + cv.h * 0.52f;
    uint32_t w = RGB(255, 255, 255);
    gfx_fill_circle(s, cx - 13 * u, cy + 15 * u, 9.5f * u, w);
    gfx_fill_circle(s, cx + 17 * u, cy + 9 * u, 9.5f * u, w);
    gfx_line(s, cx - 4.5f * u, cy + 15 * u, cx - 4.5f * u, cy - 21 * u, 4.5f * u, w);
    gfx_line(s, cx + 25.5f * u, cy + 9 * u, cx + 25.5f * u, cy - 27 * u, 4.5f * u, w);
    gfx_line(s, cx - 4.5f * u, cy - 21 * u, cx + 25.5f * u, cy - 27 * u, 9 * u, w);

    int tx = cv.x + cv.w + DP(20), tw = media_btn(r, 0).x - tx - DP(8);
    char buf[160];
    const char *items[2] = { title, artist };
    for (int k = 0; k < 2; k++) {
        int fs = k ? DP(23) : DP(27);
        font_weight_t f = k ? FONT_REGULAR : FONT_SEMIBOLD;
        snprintf(buf, sizeof(buf), "%s", items[k]);
        if (text_width(f, fs, buf) > tw) { /* oxirini "…" bilan qisqartirish */
            int n = (int)strlen(buf);
            while (n > 0) {
                n--;
                while (n > 0 && (buf[n] & 0xC0) == 0x80) n--;
                snprintf(buf + n, sizeof(buf) - (size_t)n, "…");
                if (text_width(f, fs, buf) <= tw) break;
            }
        }
        text_draw(s, f, fs, tx, r.y + (k ? DP(78) : DP(38)), k ? fg2 : fg, buf);
    }
    for (int i = 0; i < 3; i++) {
        rect_t b = media_btn(r, i);
        float bx = b.x + b.w / 2.0f, by = b.y + b.h / 2.0f;
        if (ui_pressed(b)) gfx_fill_circle(s, bx, by, DP(32), WITH_ALPHA(fg, 30));
        int kind = i == 0 ? 3 : i == 2 ? 2 : (playing ? 1 : 0);
        ui_media_icon(s, kind, bx + (kind == 0 ? DP(2) : 0), by, i == 1 ? DP(26) : DP(20), fg);
    }
    rect_t pr = rect_make(r.x + DP(24), r.y + r.h - DP(16), r.w - DP(48), DP(4));
    gfx_fill_rrect(s, pr, DP(2), WITH_ALPHA(fg, 40));
    pr.w = pr.w * (permille < 0 ? 0 : permille > 1000 ? 1000 : permille) / 1000;
    gfx_fill_rrect(s, pr, DP(2), fg);
}
