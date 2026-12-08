/* Nur OS — Soat va sekundomer. */
#include <math.h>
#include <stdio.h>
#include <time.h>

#include "../ui.h"

static int running;
static double started, accumulated; /* soniyalarda */

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static double elapsed(void) { return accumulated + (running ? now_s() - started : 0); }

static void icon(surface_t *s, rect_t r) {
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, R = r.w * 0.32f;
    gfx_fill_circle(s, cx, cy, R, RGB(255, 255, 255));
    uint32_t hand = RGB(30, 34, 48);
    gfx_line(s, cx, cy, cx, cy - R * 0.7f, r.w * 0.06f, hand);
    gfx_line(s, cx, cy, cx + R * 0.5f, cy + R * 0.15f, r.w * 0.06f, hand);
    gfx_fill_circle(s, cx, cy, r.w * 0.045f, RGB(255, 140, 60));
}

static void open_app(void) {}

static void layout(rect_t c, rect_t *dial, rect_t *sw, rect_t *b1, rect_t *b2) {
    int d = c.w * 62 / 100;
    *dial = rect_make(c.x + (c.w - d) / 2, c.y + DP(150), d, d);
    *sw = rect_make(c.x + DP(24), dial->y + d + DP(56), c.w - DP(48), DP(300));
    int bw = (sw->w - DP(56) - DP(16)) / 2;
    *b1 = rect_make(sw->x + DP(28), sw->y + sw->h - DP(116), bw, DP(88));
    *b2 = rect_make(b1->x + bw + DP(16), b1->y, bw, DP(88));
}

static void draw(surface_t *s, rect_t c) {
    gfx_fill_rect(s, c, theme.bg);
    ui_header(s, c, "Soat");
    rect_t dial, sw, b1, b2;
    layout(c, &dial, &sw, &b1, &b2);

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);

    /* Analog soat */
    float cx = dial.x + dial.w * 0.5f, cy = dial.y + dial.h * 0.5f, R = dial.w * 0.5f;
    gfx_fill_circle(s, cx, cy, R, theme.surface);
    for (int i = 0; i < 60; i++) {
        float a = i * (float)M_PI / 30.0f;
        float in = i % 5 == 0 ? R * 0.84f : R * 0.9f;
        gfx_line(s, cx + sinf(a) * in, cy - cosf(a) * in, cx + sinf(a) * R * 0.94f, cy - cosf(a) * R * 0.94f,
                 i % 5 == 0 ? DP(5) : DP(2), i % 5 == 0 ? theme.text : theme.text2);
    }
    float sec = tm.tm_sec + ts.tv_nsec / 1e9f;
    float min = tm.tm_min + sec / 60.0f, hr = (tm.tm_hour % 12) + min / 60.0f;
    float ah = hr * (float)M_PI / 6.0f, am = min * (float)M_PI / 30.0f, as = sec * (float)M_PI / 30.0f;
    gfx_line(s, cx, cy, cx + sinf(ah) * R * 0.5f, cy - cosf(ah) * R * 0.5f, DP(12), theme.text);
    gfx_line(s, cx, cy, cx + sinf(am) * R * 0.74f, cy - cosf(am) * R * 0.74f, DP(8), theme.text);
    gfx_line(s, cx - sinf(as) * R * 0.15f, cy + cosf(as) * R * 0.15f, cx + sinf(as) * R * 0.8f,
             cy - cosf(as) * R * 0.8f, DP(3), RGB(255, 120, 50));
    gfx_fill_circle(s, cx, cy, DP(9), RGB(255, 120, 50));

    char buf[64];
    snprintf(buf, sizeof(buf), "%s, %d-%s", uz_weekdays[tm.tm_wday], tm.tm_mday, uz_months[tm.tm_mon]);
    text_draw_in(s, FONT_REGULAR, DP(28), rect_make(c.x, dial.y - DP(56), c.w, DP(40)), ALIGN_CENTER, theme.text2, buf);

    /* Sekundomer */
    gfx_fill_rrect(s, sw, DP(32), theme.surface);
    text_draw(s, FONT_SEMIBOLD, DP(22), sw.x + DP(28), sw.y + DP(24), theme.text2, "SEKUNDOMER");
    double e = elapsed();
    int cs = (int)(e * 100) % 100, ss = (int)e % 60, mm = (int)e / 60;
    snprintf(buf, sizeof(buf), "%02d:%02d.%02d", mm, ss, cs);
    text_draw_in(s, FONT_LIGHT, DP(84), rect_make(sw.x, sw.y + DP(60), sw.w, DP(110)), ALIGN_CENTER, theme.text, buf);
    ui_button(s, b1, running ? "To'xtatish" : "Boshlash", running ? theme.danger : theme.accent, RGB(255, 255, 255), DP(28));
    ui_button(s, b2, "Nolga qaytarish", theme.surface2, theme.text, DP(26));
}

static void event(const event_t *ev, rect_t c) {
    rect_t dial, sw, b1, b2;
    layout(c, &dial, &sw, &b1, &b2);
    if (ui_tapped(ev, b1)) {
        if (running) accumulated += now_s() - started;
        else started = now_s();
        running = !running;
    }
    if (ui_tapped(ev, b2)) {
        running = 0;
        accumulated = 0;
    }
}

static int tick(void) { return 1; }

const app_t app_clock = {
    .id = "clock", .title = "Soat",
    .c1 = RGB(255, 170, 70), .c2 = RGB(250, 110, 60),
    .icon = icon, .open = open_app, .draw = draw, .event = event, .tick = tick,
};
