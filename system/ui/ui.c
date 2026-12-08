/* Nur OS — mavzu va umumiy vidjetlar. */
#include "ui.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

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
    return ev->type == EV_POINTER_UP && rect_contains(r, ptr.start_x, ptr.start_y) && rect_contains(r, ev->x, ev->y);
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

    int bx = body.x - DP(16);
    for (int i = 0; i < 4; i++) {
        int bar_h = DP(6) + i * DP(4);
        gfx_fill_rrect(s, rect_make(bx - (3 - i) * DP(8) - DP(5), by + bh - bar_h, DP(5), bar_h), DP(2),
                       i < 3 ? fg : WITH_ALPHA(fg, 90));
    }
}

void ui_app_icon(surface_t *s, const app_t *a, rect_t r) {
    gfx_shadow(s, rect_make(r.x, r.y + DP(6), r.w, r.h), r.w / 4, DP(18), RGBA(0, 0, 0, 70));
    gfx_rrect_vgradient(s, r, r.w * 28 / 100, a->c1, a->c2);
    if (a->icon) a->icon(s, r);
}

void ui_request_reboot(void) {
    sync();
    if (getpid() != 1) kill(1, SIGUSR1);
}

void ui_request_poweroff(void) {
    sync();
    if (getpid() != 1) kill(1, SIGUSR2);
}
